// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef CORE_CORPUS_INDEX_HPP
#define CORE_CORPUS_INDEX_HPP

#include <core/core_types.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nesso::core
{

inline constexpr std::uint32_t CORPUS_VERSION = 3;
inline constexpr std::uint32_t NO_DISTINCT = std::numeric_limits<std::uint32_t>::max();
inline constexpr std::size_t CORPUS_CHECKSUM_OFFSET = 112;
inline constexpr std::size_t CORPUS_CHECKSUM_BYTES = 16;

using CorpusChecksum = std::array<std::byte, CORPUS_CHECKSUM_BYTES>;

using CorpusPolicy = std::map<std::string, std::string, std::less<>>;

/// Optional policy key naming the prompt-prefix rule and its version.
inline constexpr std::string_view EMBED_PREFIX_KEY = "embed.prefix";
/// Value of `EMBED_PREFIX_KEY` for a corpus written before the key existed.
inline constexpr std::string_view EMBED_PREFIX_UNRECORDED = "none";

/// `embed.prefix` of `policy`, or `EMBED_PREFIX_UNRECORDED` when the key is
/// absent.
[[nodiscard]] auto EmbedPrefixOf(const CorpusPolicy &policy) -> std::string_view;

/// Optional policy key naming which part of each line was embedded and the
/// version of that rule (`parser::HEADER_RULE_VERSION`).
inline constexpr std::string_view EMBED_TEXT_KEY = "embed.text";
/// Value of `EMBED_TEXT_KEY` for a corpus written before the key existed: the
/// whole line was embedded.
inline constexpr std::string_view EMBED_TEXT_UNRECORDED = "line";

/// `embed.text` of `policy`, or `EMBED_TEXT_UNRECORDED` when the key is absent.
[[nodiscard]] auto EmbedTextOf(const CorpusPolicy &policy) -> std::string_view;

struct LogChunk
{
    std::string text;
    std::uint64_t line_number = 0;
    std::string source;
    std::uint64_t byte_offset = 0;
    bool array_element = false;
    std::uint64_t byte_length = 0;
};

struct CorpusChunk
{
    LogChunk chunk{};
    std::vector<float> embedding;
};

struct SourceInfo
{
    std::string path;
    std::uint64_t size = 0;
    std::int64_t modified_time = 0;
    bool tracked = false;
    std::string json_field = "message";
    bool stored_only = false;
    /// Where the source is read again. Empty until `MapCorpusFile` or
    /// `SourceInfoFor` sets it. Mapping uses `path` unless it finds a relative
    /// `path` next to the corpus file. Not written to the corpus.
    std::filesystem::path location = {};
};

struct CorpusLine
{
    std::uint64_t line_number = 0;
    std::uint64_t byte_offset = 0;
    std::uint64_t byte_length = 0;
    std::uint32_t source_index = 0;
    std::uint32_t distinct_id = NO_DISTINCT;
    bool array_element = false;
    std::optional<std::string_view> stored_text = std::nullopt;
};

/// One corpus line's BM25 postings: `|D|` and unique `(termId, tf)` pairs.
struct LexicalLinePostings
{
    std::uint32_t length = 0;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> entries;
};

/// Lexical readiness of a mapped corpus for hybrid/lexical/`auto` search.
/// Corrupt postings still fail at map time; only missing or stale policy is
/// soft.
enum class LexicalStatus : std::uint8_t
{
    Ok,
    Missing,
    VersionMismatch
};

/// Capture metadata used to detect changes before re-reading a source.
[[nodiscard]] auto SourceInfoFor(const std::filesystem::path &path, std::string_view json_field)
    -> std::expected<SourceInfo, EngineError>;

/// Failure from `MapCorpusFile`. `version` is set when the header named a
/// format version, including one this build does not read.
struct CorpusMapFailure
{
    EngineError code = EngineError::CorruptDatabase;
    std::optional<std::uint32_t> version;
};

struct MappedCorpusFile;

namespace detail
{
struct CorpusWriterAccess;
} // namespace detail

/// Text and matrix views remain valid while the mapped corpus is alive.
class MappedCorpus
{
  public:
    ~MappedCorpus();
    MappedCorpus(const MappedCorpus &) = delete;
    auto operator=(const MappedCorpus &) -> MappedCorpus & = delete;
    MappedCorpus(MappedCorpus &&) noexcept;
    auto operator=(MappedCorpus &&) noexcept -> MappedCorpus &;

    [[nodiscard]] auto Policy() const noexcept -> const CorpusPolicy &;
    [[nodiscard]] auto Dimensions() const noexcept -> std::uint32_t;
    [[nodiscard]] auto Sources() const noexcept -> std::span<const SourceInfo>;
    [[nodiscard]] auto Lines() const noexcept -> std::span<const CorpusLine>;
    [[nodiscard]] auto Texts() const noexcept -> std::span<const std::string_view>;
    [[nodiscard]] auto Matrix() const noexcept -> std::span<const float>;
    /// Sorted unique lexical terms; ids in `LexicalPostings()` index this table.
    [[nodiscard]] auto LexicalDictionary() const noexcept -> std::span<const std::string_view>;
    /// One posting list per corpus line, including skipped lines.
    [[nodiscard]] auto LexicalPostings() const noexcept -> std::span<const LexicalLinePostings>;
    /// Soft lexical gate for non-dense modes. Dense search ignores this.
    [[nodiscard]] auto GetLexicalStatus() const noexcept -> LexicalStatus;
    /// Corpus `lexical.terms` policy value when present; empty when absent.
    [[nodiscard]] auto CorpusLexicalTermsVersion() const noexcept -> std::string_view;

  private:
    struct Impl;
    friend auto MapCorpusFile(const std::filesystem::path &path) -> std::expected<MappedCorpusFile, CorpusMapFailure>;
    explicit MappedCorpus(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

/// Spills ordered line records and distinct texts/vectors before atomically
/// replacing the destination.
class CorpusWriter
{
  public:
    ~CorpusWriter();
    CorpusWriter(const CorpusWriter &) = delete;
    auto operator=(const CorpusWriter &) -> CorpusWriter & = delete;
    CorpusWriter(CorpusWriter &&) noexcept;
    auto operator=(CorpusWriter &&other) noexcept -> CorpusWriter &;

    [[nodiscard]] static auto Create(const std::filesystem::path &path, CorpusPolicy policy)
        -> std::expected<CorpusWriter, EngineError>;
    [[nodiscard]] auto AddSource(SourceInfo source) -> std::expected<std::uint32_t, EngineError>;
    /// Reserve a distinct id before its embedding is available, so lines can be
    /// streamed immediately.
    [[nodiscard]] auto ReserveDistinct(std::string_view text) -> std::expected<std::uint32_t, EngineError>;
    /// Write vectors in distinct-id order. Every reserved id must have a vector
    /// before finish.
    [[nodiscard]] auto AddVector(std::uint32_t distinct_id, std::span<const float> embedding)
        -> std::expected<void, EngineError>;
    [[nodiscard]] auto AddDistinct(std::string_view text, std::span<const float> embedding)
        -> std::expected<std::uint32_t, EngineError>;
    /// `lineTerms.size()` must equal `lines.size()`. Each entry is the term
    /// multiset for that line (`LexicalTerms`); skipped lines use an empty list.
    [[nodiscard]] auto AddLines(std::span<const CorpusLine> lines, std::span<const std::vector<std::string>> line_terms)
        -> std::expected<void, EngineError>;
    [[nodiscard]] auto Finish() -> std::expected<void, EngineError>;

  private:
    friend struct detail::CorpusWriterAccess;
    struct Impl;
    explicit CorpusWriter(std::unique_ptr<Impl> impl);
    static void DiscardSpills(Impl *impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

/// A mapped corpus and the format version stored in its header.
struct MappedCorpusFile
{
    MappedCorpus corpus;
    std::uint32_t version = 0;
};

/// Maps `path`. A header version is returned on success and on failure,
/// including when that version is not supported. A relative source path names
/// the file from the directory `index` ran in, which the corpus does not record,
/// so each source's `location` is that path next to the corpus file when a file
/// is there, and the path itself otherwise. A file in the current directory
/// that still has the recorded size and time is kept over one next to the
/// corpus that does not.
[[nodiscard]] auto MapCorpusFile(const std::filesystem::path &path)
    -> std::expected<MappedCorpusFile, CorpusMapFailure>;

/// Expands distinct vectors for callers that need owned per-line chunks.
/// First 16 bytes of the SHA-256 of a whole corpus file, with the checksum
/// field itself read as zeros. `file` must be at least one header long.
[[nodiscard]] auto ComputeCorpusChecksum(std::span<const std::byte> file) -> CorpusChecksum;

[[nodiscard]] auto ReadCorpusFile(const std::filesystem::path &path)
    -> std::expected<std::vector<CorpusChunk>, EngineError>;

/// True when the file at `path` starts with the corpus magic (`NESC`). False
/// when it is shorter, starts otherwise, or cannot be read. The version and
/// the rest of the file are not checked.
[[nodiscard]] auto HasCorpusMagic(const std::filesystem::path &path) -> bool;

} // namespace nesso::core

#endif // CORE_CORPUS_INDEX_HPP

// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_NESSO_HPP
#define NESSO_NESSO_HPP

#include <nesso/field_filter.hpp>

#include <core/embedding_cache.hpp>
#include <parser/archive_source.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nesso
{

enum class ErrorKind : uint8_t
{
    EmbedderLoad,
    Parse,
    Embed,
    QueryEmbed,
    IndexBuild,
    Search,
    EmptyInput,
    NoMatches,
    CorpusRead,
    CorpusWrite,
    CorpusLoad
};

/// Layer failure carried by `Error`. `None` is the no-match outcome.
enum class ErrorCause : uint8_t
{
    None,
    FileOpen,
    UnsupportedFormat,
    BinaryFile,
    CorruptGzip,
    CorruptArchive,
    EncryptedArchive,
    ArchiveLimit,
    VocabLoad,
    Tokenization,
    ModelLoad,
    Inference,
    InvalidInput,
    MismatchedDimensions,
    EmptyEmbedding,
    CorruptFile,
    UnsupportedCorpusVersion,
    ModelMismatch,
    SourceChanged,
    EmptyFile,
    NothingIndexable,
    EmptyCorpus,
    OutputIsInput,
    NoLexicalPostings,
    LexicalTermsMismatch,
    CorpusLimitsExceeded,
    TooManyEventTypes,
    OutputNotCorpus
};

/// Ranking mode requested on `grep` / `search` (`--mode`).
enum class SearchMode : uint8_t
{
    Auto,
    Hybrid,
    Dense,
    Lexical
};

struct StaleSource
{
    std::string path;
    bool missing = false;
    bool unreadable = false;
};

/// Per-bundle archive members skipped without ranking (directories, links,
/// binary).
struct BundleSkipSummary
{
    std::string path;
    size_t directories = 0;
    size_t symlinks = 0;
    size_t hardlinks = 0;
    size_t other = 0;
    size_t binary = 0;
};

[[nodiscard]] inline auto BundleSkipTotal(const BundleSkipSummary &summary) -> size_t
{
    return summary.directories + summary.symlinks + summary.hardlinks + summary.other + summary.binary;
}

/// One stderr line for a bundle skip summary. Empty when
/// `BundleSkipTotal(summary)` is 0.
[[nodiscard]] auto FormatBundleSkipSummary(const BundleSkipSummary &summary) -> std::string;

/// First identity key that differs between a corpus and the loaded model.
/// `stored` is the corpus value, `loaded` the value of the loaded model.
struct ModelMismatchDetail
{
    std::string key;
    std::string stored;
    std::string loaded;
};

/// Failure of a Nesso operation.
///
/// `cause` names the layer failure. `path`, the skip counters, and
/// `truncatedLines` are set when the failure concerns a file or happens after
/// parsing. `note` is an extra sentence, used when the model directories were
/// listed. On `EmptyInput` it is the zero-chunk `index` check hint.
struct Error
{
    ErrorKind kind{};
    ErrorCause cause = ErrorCause::None;
    std::filesystem::path path;
    size_t skipped_lines = 0;
    size_t empty_lines = 0;
    size_t malformed_lines = 0;
    size_t missing_field_lines = 0;
    size_t truncated_lines = 0;
    size_t binary_entries = 0;
    std::string json_field = "message";
    /// The caller passed the JSON field, so the hint must not say to set it.
    bool json_field_explicit = false;
    /// Top-level string keys from the first JSON objects that lacked the field.
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::vector<std::string> present_fields{};
    size_t field_sample_lines = 0;
    bool selected_field_not_string = false;
    bool present_fields_truncated = false;
    std::string note;
    std::vector<StaleSource> stale_sources;
    std::vector<BundleSkipSummary> bundle_skips;
    bool policy_mismatch = false;
    std::optional<std::uint32_t> corpus_version;
    /// Set on `ModelMismatch`. The values are raw corpus and model text;
    /// escape them before they reach a terminal.
    std::optional<ModelMismatchDetail> model_mismatch;
    /// What the field filters did, set on a no-match when a filter was given.
    // NOLINTNEXTLINE(readability-redundant-member-init)
    FilterCounts filter{};
};

/// Phrase for `cause`, used after the operation sentence.
[[nodiscard]] auto Describe(ErrorCause cause) -> std::string_view;

/// One stderr line for `error`. Empty when the outcome is no match.
/// `EmptyInput` is a reason, without an "Error:" prefix. A non-empty `note` on
/// `EmptyInput` is the zero-chunk `index` line. When no line is indexable
/// because lines lack the JSON field, the message names the field and says to
/// set `field_option` (the flag or argument that selects it), unless
/// `json_field_explicit` is set. A sample of the objects lists their top-level
/// string fields.
[[nodiscard]] auto Message(const Error &error, std::string_view field_option = "--json-field") -> std::string;

inline constexpr size_t DEFAULT_TEXT_TOP_K = 5;

/// Other line numbers kept on a collapsed row, after the best line.
inline constexpr std::size_t MAX_COLLAPSED_LINES = 8;

struct TextResults;

/// Watches a `grep` while it embeds. Both calls run on the thread that called
/// `Nesso::Grep`.
class GrepObserver
{
  public:
    GrepObserver(const GrepObserver &) = delete;
    auto operator=(const GrepObserver &) -> GrepObserver & = delete;
    GrepObserver(GrepObserver &&) = delete;
    auto operator=(GrepObserver &&) -> GrepObserver & = delete;
    virtual ~GrepObserver() = default;

    /// The dense top-k after a flush that embedded new lines, only when its
    /// ordered (line, score) list changed. Rows are always dense, in every
    /// mode, and are not the final ranking. `lines_done` of `lines_total`
    /// input lines are scored. The progress line is drawn again after the
    /// call.
    virtual void OnProvisional(const TextResults &results, size_t lines_done, size_t lines_total) = 0;

    /// Called once per `Grep`, on success and on error, before the progress
    /// line ends. The progress line is drawn again after the call.
    virtual void OnScanDone() noexcept = 0;

  protected:
    GrepObserver() = default;
};

struct GrepRequest
{
    std::string query;
    std::vector<std::filesystem::path> files;
    size_t top_k = DEFAULT_TEXT_TOP_K;
    std::string json_field = "message";
    /// The caller passed `json_field`, so a missing-field error does not say to set it.
    bool json_field_explicit = false;
    bool progress = false;
    bool json = false;
    SearchMode mode = SearchMode::Auto;
    /// One row per masked dedup key. `-k` then counts groups.
    bool group = false;
    /// One row per identical message text. `top_k` then counts those rows.
    /// The command line leaves this off.
    bool collapse = false;
    /// 0 lists matches. N follows the traces of the top N hits instead, and
    /// `top_k` is then N.
    size_t trace = 0;
    /// Caps for tar and zip bundles. Plain files ignore them.
    nesso::parser::ArchiveLimits archive_limits{};
    /// Not owned. When set, `Grep` reports provisional dense results to it.
    /// The final results do not change.
    GrepObserver *observer = nullptr;
    /// Experimental. Only lines that pass are ranked, grouped, and counted
    /// against `top_k`. The rows of `trace` are not filtered.
    // NOLINTNEXTLINE(readability-redundant-member-init)
    FieldFilter filter{};
};

struct IndexRequest
{
    std::vector<std::filesystem::path> files;
    std::filesystem::path output;
    std::string json_field = "message";
    /// The caller passed `json_field`, so a missing-field error does not say to set it.
    bool json_field_explicit = false;
    bool progress = false;
    /// Caps for tar and zip bundles. Plain files ignore them.
    nesso::parser::ArchiveLimits archive_limits{};
};

struct SearchRequest
{
    std::string query;
    std::filesystem::path index;
    size_t top_k = DEFAULT_TEXT_TOP_K;
    bool json = false;
    SearchMode mode = SearchMode::Auto;
    /// One row per masked dedup key. `-k` then counts groups.
    bool group = false;
    /// One row per identical message text. `top_k` then counts those rows.
    /// The command line leaves this off.
    bool collapse = false;
    /// 0 lists matches. N follows the traces of the top N hits instead, and
    /// `top_k` is then N.
    size_t trace = 0;
    /// Experimental. Slots come from reading each source again, so lines of
    /// stdin, archive members, and changed or missing sources never pass.
    // NOLINTNEXTLINE(readability-redundant-member-init)
    FieldFilter filter{};
};

struct TextMatch
{
    std::string source;
    uint64_t line = 0;
    float score = 0.0F;
    std::string text;
    bool array_element = false;
    uint32_t occurrences = 1;
    /// Identical-text copies collapsed into this row, including this line.
    /// 1 when collapse is off. Other line numbers are `also_lines`, capped.
    uint32_t repeats = 1;
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::vector<uint64_t> also_lines{};
    /// Effective mode after routing: `dense`, `hybrid`, or `lexical`.
    std::string mode = "dense";
    std::optional<float> dense;
    std::optional<float> lexical;
    // The line's own ids, empty when it has none. The braces let a partial
    // aggregate compile under -Wmissing-field-initializers.
    // NOLINTBEGIN(readability-redundant-member-init)
    std::string trace_id{};
    std::string span_id{};
    // NOLINTEND(readability-redundant-member-init)
};

/// One line of a followed trace.
struct TraceRow
{
    std::string source;
    uint64_t line = 0;
    bool array_element = false;
    std::string text;
    std::string span_id;
};

/// Every line that shares one trace id, ordered as `FollowTraces` says.
struct FollowedTrace
{
    std::string trace_id;
    /// Rank of the best hit that has this id, from 1.
    size_t rank = 0;
    // NOLINTNEXTLINE(readability-redundant-member-init): designated initializers omit it.
    std::vector<TraceRow> rows{};
    size_t sources = 0;
    /// Rows without a timestamp.
    size_t untimed = 0;
    /// Rows whose source could not be re-read.
    size_t unverified = 0;
};

/// A hit that was not followed.
struct UnfollowedHit
{
    size_t rank = 0;
    /// Its source could not be re-read, so its id is unknown.
    bool unavailable = false;
};

struct TraceResults
{
    std::vector<FollowedTrace> traces;
    std::vector<UnfollowedHit> unfollowed;
    /// Kept input lines that have no trace id.
    size_t lines_without_trace = 0;
};

struct TextResults
{
    std::vector<TextMatch> matches;
    size_t skipped_lines = 0;
    size_t empty_lines = 0;
    size_t malformed_lines = 0;
    size_t missing_field_lines = 0;
    size_t truncated_lines = 0;
    size_t binary_entries = 0;
    std::string json_field = "message";
    bool multiple_sources = false;
    std::vector<StaleSource> stale_sources;
    std::vector<BundleSkipSummary> bundle_skips;
    bool policy_mismatch = false;
    /// When true, CLI prints the lexical→hybrid fallback warning.
    bool lexical_fallback = false;
    /// When true, each match is one masked dedup key and text output prints
    /// `occurrences`.
    bool grouped = false;
    /// Set when the request asked to follow traces. `matches` then holds the
    /// hits that were followed from, and is not what is printed.
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::optional<TraceResults> trace{};
    /// What the field filters did. Not active when no filter was given.
    // NOLINTNEXTLINE(readability-redundant-member-init)
    FilterCounts filter{};
};

struct IndexSummary
{
    size_t chunks = 0;
    size_t skipped_lines = 0;
    size_t empty_lines = 0;
    size_t malformed_lines = 0;
    size_t missing_field_lines = 0;
    size_t truncated_lines = 0;
    size_t binary_entries = 0;
    std::string json_field = "message";
    std::vector<BundleSkipSummary> bundle_skips;
};

struct Config
{
    std::optional<std::filesystem::path> model_dir;
    // 0 selects the embedder default. A positive value is the CPU budget from
    // --threads or NESSO_THREADS. For int8, a budget of 4 or less is that many
    // single-thread sessions on x86. aarch64 uses at least two intra-op threads.
    // search opens one session at that intra-op width; index and grep keep the pool.
    size_t threads = 0;
    /// `--cache` or `NESSO_CACHE=1` on `grep` and `index` (ADR 0020). Off
    /// unless asked; `nesso mcp` never turns it on.
    bool cache = false;
    /// `--cache-max-bytes` or `NESSO_CACHE_MAX_BYTES`: the cap on allocated
    /// bytes under the cache's `embeddings/v1/`.
    std::uint64_t cache_max_bytes = nesso::core::DEFAULT_CACHE_MAX_BYTES;
    /// The `nesso` cache directory. Empty means `$XDG_CACHE_HOME/nesso`, else
    /// `$HOME/.cache/nesso`. Tests set it.
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::filesystem::path cache_dir{};
};

namespace embed
{
class Embedder;
} // namespace embed

/// What `stat` says about a file, following a symbolic link: its device and
/// inode, its size, and its modification and change times to the nanosecond.
/// A rewrite that restores the size and the modification time still changes
/// the change time, which a user cannot set.
struct FileStamp
{
    std::uintmax_t device = 0;
    std::uintmax_t inode = 0;
    std::intmax_t size = 0;
    std::intmax_t modified_seconds = 0;
    std::intmax_t modified_nanoseconds = 0;
    std::intmax_t changed_seconds = 0;
    std::intmax_t changed_nanoseconds = 0;

    friend auto operator==(const FileStamp &, const FileStamp &) -> bool = default;
};

/// The stamp of `path`, or nothing when `stat` fails.
[[nodiscard]] auto ReadFileStamp(const std::filesystem::path &path) -> std::optional<FileStamp>;

/// The query-independent part of `grep` over one source set (ADR 0026): every
/// line that passed the filter, in input order, the distinct texts, the BM25
/// index, and, once a call embeds them, the vectors of the distinct texts.
/// `Nesso::PrepareGrep` builds it and `Nesso::RankPreparedGrep` ranks a query
/// against it, as often as needed, with the results a fresh `Nesso::Grep` gives.
/// Move-only. It holds no file open and does not notice a file that changes.
class PreparedGrep
{
  public:
    PreparedGrep(const PreparedGrep &) = delete;
    auto operator=(const PreparedGrep &) -> PreparedGrep & = delete;
    PreparedGrep(PreparedGrep &&) noexcept;
    auto operator=(PreparedGrep &&) noexcept -> PreparedGrep &;
    ~PreparedGrep();

    /// The files the state was read from, expanded as `grep` expands them: the
    /// arguments in order, each directory replaced by its regular files sorted
    /// by path bytes.
    [[nodiscard]] auto Files() const noexcept -> std::span<const std::filesystem::path>;

    /// An estimate of the heap bytes the state holds: the lines, the distinct
    /// texts, the BM25 index and the vectors, counted by the capacity of their
    /// buffers. It leaves out allocator overhead. It grows when a call embeds
    /// the distinct texts.
    [[nodiscard]] auto ApproxBytes() const noexcept -> std::size_t;

    /// Defined in the grep translation unit.
    struct Impl;

  private:
    friend class Nesso;
    explicit PreparedGrep(std::unique_ptr<Impl> impl) noexcept;

    std::unique_ptr<Impl> impl_;
};

class Nesso
{
  public:
    explicit Nesso(Config config);
    /// Uses `embedder` and does not load a model from `config`.
    Nesso(Config config, std::unique_ptr<embed::Embedder> embedder);
    ~Nesso();
    Nesso(const Nesso &) = delete;
    auto operator=(const Nesso &) -> Nesso & = delete;
    Nesso(Nesso &&) noexcept;
    auto operator=(Nesso &&) noexcept -> Nesso &;

    [[nodiscard]] auto Grep(const GrepRequest &input) const -> std::expected<TextResults, Error>;
    /// Reads `files` with `json_field`, `archive_limits` and `filter`, and
    /// returns the prepared state, or the read, empty-input or filter error a
    /// `Grep` over the same files gives. Loads no model. The query, mode,
    /// `top_k`, `group`, `collapse`, `trace`, `progress` and `observer` are not read.
    [[nodiscard]] static auto PrepareGrep(const GrepRequest &input) -> std::expected<PreparedGrep, Error>;
    /// Ranks `input` against `prepared`: the query, mode, `top_k`, `group`,
    /// `collapse` and `trace` come from `input`, and the source set from
    /// `prepared`. The results equal those of a `Grep` over the prepared files.
    /// It reports no progress and no provisional results. The first call that
    /// ranks densely embeds the distinct texts; later calls reuse the vectors
    /// while the embedder is the same.
    [[nodiscard]] auto RankPreparedGrep(PreparedGrep &prepared, const GrepRequest &input) const
        -> std::expected<TextResults, Error>;
    /// `files` expanded as `Grep` and `PrepareGrep` expand them, or the error a
    /// `Grep` over them gives when expansion fails.
    [[nodiscard]] static auto ExpandGrepFiles(std::span<const std::filesystem::path> files)
        -> std::expected<std::vector<std::filesystem::path>, Error>;
    /// Counts the times a loaded embedder was replaced by another, as when a
    /// `Grep` follows a `Search` that loaded a single session. Starts at 0. The
    /// first load does not count. Vectors a caller keeps from before a change
    /// came from an embedder that is gone.
    [[nodiscard]] auto EmbedderGeneration() const noexcept -> std::uint64_t { return embedder_generation_; }
    [[nodiscard]] auto Index(const IndexRequest &input) const -> std::expected<IndexSummary, Error>;
    [[nodiscard]] auto Search(const SearchRequest &request) const -> std::expected<TextResults, Error>;

  private:
    [[nodiscard]] auto Embedder() const -> std::expected<const embed::Embedder *, Error>;
    // `one_session` is search. Index and grep pass false.
    [[nodiscard]] auto LoadEmbedder(bool one_session) const -> std::expected<const embed::Embedder *, Error>;
    [[nodiscard]] auto LoadSearchEmbedder() const -> std::expected<const embed::Embedder *, Error>;

    Config config_;
    // Created on first use. const operations share that cache.
    mutable std::unique_ptr<embed::Embedder> embedder_;
    // An embedder passed to the constructor is not replaced. A factory embedder
    // opened for search is one session; grep and index in the same process
    // replace it with the full pool.
    mutable bool embedder_injected_ = false;
    mutable bool embedder_single_ = false;
    mutable std::uint64_t embedder_generation_ = 0;
};

} // namespace nesso

#endif // NESSO_NESSO_HPP

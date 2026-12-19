// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_CLI_GREP_SESSION_HPP
#define NESSO_CLI_GREP_SESSION_HPP

#include "nesso/nesso.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace nesso::cli
{

/// The default of `nesso mcp --session-memory`, 1 GiB: room for the prepared
/// state of a 1,000,000-line log (about 650 MB on BGL, mostly its BM25 index)
/// or of several smaller ones (about 75 MB for 100,000 lines).
inline constexpr std::uint64_t DEFAULT_SESSION_MEMORY_BYTES = std::uint64_t{1024} * 1024 * 1024;

/// How close to the time a state is built a file's modification or change time
/// may be before the state is not kept. A file that changes again within one
/// timestamp tick of a coarse file system keeps its stamp, so a state built
/// that close to a change could miss a later one.
inline constexpr std::chrono::nanoseconds DEFAULT_RACY_MARGIN = std::chrono::seconds{2};

struct GrepSessionOptions
{
    /// The bound on the estimated bytes of all kept states. 0 keeps nothing,
    /// and every call is a plain `Nesso::Grep`.
    std::uint64_t max_bytes = DEFAULT_SESSION_MEMORY_BYTES;
    std::chrono::nanoseconds racy_margin = DEFAULT_RACY_MARGIN;
};

/// The `grep` calls of one `nesso mcp` session (ADR 0026). Keeps the prepared
/// state of each source set it read, so a later call over the same unchanged
/// files ranks without reading, parsing or embedding them again, and returns
/// what a fresh `Nesso::Grep` returns.
///
/// A source set is the expanded files, each with its `FileStamp`, plus
/// `json_field`, `archive_limits` and the field filter. A state is kept only
/// when the files' stamps are the same before and after the read, none of them
/// is within the racy margin of the build time or later than it, and the call
/// ranked without an error. Any change to a stamp, or a file added to or gone
/// from a directory, makes the next call read again. The estimated bytes of all
/// kept states stay within `max_bytes`: whole states are dropped, least recently
/// used first, and a state larger than the bound is not kept. When the
/// embedder of `nesso` is replaced, every kept state is dropped. Input from `-`
/// is never kept. One call at a time: there is no lock.
class GrepSession
{
  public:
    /// `nesso` must outlive the session.
    explicit GrepSession(const Nesso &nesso, GrepSessionOptions options = {});

    [[nodiscard]] auto Grep(const GrepRequest &request) -> std::expected<TextResults, Error>;

    /// Kept states and their estimated bytes, for tests.
    [[nodiscard]] auto KeptStates() const noexcept -> std::size_t { return kept_.size(); }
    [[nodiscard]] auto KeptBytes() const noexcept -> std::uint64_t;

  private:
    struct Key
    {
        std::vector<std::filesystem::path> files;
        std::vector<FileStamp> stamps;
        std::string json_field;
        bool json_field_explicit = false;
        nesso::parser::ArchiveLimits archive_limits;
        FieldFilter filter;

        friend auto operator==(const Key &, const Key &) -> bool = default;
    };

    struct Kept
    {
        Key key;
        PreparedGrep state;
        std::uint64_t bytes = 0;
        std::uint64_t last_used = 0;
    };

    [[nodiscard]] static auto KeyOf(const GrepRequest &request) -> std::optional<Key>;
    [[nodiscard]] auto Racy(const Key &key) const -> bool;
    /// Drops kept states, least recently used first, other than `keep`, until
    /// the kept bytes fit the bound. Drops `keep` too when it alone does not fit.
    void Fit(const Kept *keep);
    /// Drops every kept state when the embedder changed since the last check.
    void CheckEmbedder();

    const Nesso *nesso_;
    GrepSessionOptions options_;
    std::vector<Kept> kept_;
    std::uint64_t clock_ = 0;
    std::uint64_t embedder_generation_ = 0;
};

} // namespace nesso::cli

#endif // NESSO_CLI_GREP_SESSION_HPP

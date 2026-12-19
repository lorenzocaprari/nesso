// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <cli/grep_session.hpp>

#include "nesso/nesso.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

namespace nesso::cli
{

GrepSession::GrepSession(const Nesso &nesso, GrepSessionOptions options)
    : nesso_(&nesso), options_(options), embedder_generation_(nesso.EmbedderGeneration())
{
}

auto GrepSession::KeptBytes() const noexcept -> std::uint64_t
{
    std::uint64_t bytes = 0;
    for (const Kept &kept : kept_)
    {
        bytes += kept.bytes;
    }
    return bytes;
}

auto GrepSession::KeyOf(const GrepRequest &request) -> std::optional<Key>
{
    if (std::ranges::any_of(request.files, [](const std::filesystem::path &file) -> bool { return file == "-"; }))
    {
        return std::nullopt;
    }
    auto files = Nesso::ExpandGrepFiles(request.files);
    if (!files)
    {
        return std::nullopt;
    }
    Key key{.files = std::move(*files),
            .stamps = {},
            .json_field = request.json_field,
            .json_field_explicit = request.json_field_explicit,
            .archive_limits = request.archive_limits,
            .filter = request.filter};
    key.stamps.reserve(key.files.size());
    for (const std::filesystem::path &file : key.files)
    {
        const std::optional<FileStamp> stamp = ReadFileStamp(file);
        if (!stamp)
        {
            return std::nullopt;
        }
        key.stamps.push_back(*stamp);
    }
    return key;
}

static auto Nanoseconds(std::intmax_t seconds, std::intmax_t nanoseconds) -> std::chrono::nanoseconds
{
    return std::chrono::seconds{seconds} + std::chrono::nanoseconds{nanoseconds};
}

auto GrepSession::Racy(const Key &key) const -> bool
{
    const std::chrono::nanoseconds built = std::chrono::system_clock::now().time_since_epoch();
    const std::chrono::nanoseconds newest_safe = built - options_.racy_margin;
    return std::ranges::any_of(key.stamps,
                               [newest_safe](const FileStamp &stamp) -> bool
                               {
                                   return Nanoseconds(stamp.modified_seconds, stamp.modified_nanoseconds) >
                                              newest_safe ||
                                          Nanoseconds(stamp.changed_seconds, stamp.changed_nanoseconds) > newest_safe;
                               });
}

void GrepSession::CheckEmbedder()
{
    if (nesso_->EmbedderGeneration() != embedder_generation_)
    {
        kept_.clear();
        embedder_generation_ = nesso_->EmbedderGeneration();
    }
}

void GrepSession::Fit(const Kept *keep)
{
    while (KeptBytes() > options_.max_bytes)
    {
        auto oldest = kept_.end();
        for (auto kept = kept_.begin(); kept != kept_.end(); ++kept)
        {
            if (&*kept != keep && (oldest == kept_.end() || kept->last_used < oldest->last_used))
            {
                oldest = kept;
            }
        }
        if (oldest == kept_.end())
        {
            // Only `keep` is left, and it alone is over the bound.
            kept_.clear();
            return;
        }
        // Erasing moves the later states down by one, `keep` among them.
        if (keep != nullptr && keep > &*oldest)
        {
            keep = std::prev(keep);
        }
        kept_.erase(oldest);
    }
}

auto GrepSession::Grep(const GrepRequest &request) -> std::expected<TextResults, Error>
{
    if (options_.max_bytes == 0)
    {
        return nesso_->Grep(request);
    }
    CheckEmbedder();
    const std::optional<Key> before = KeyOf(request);
    if (!before)
    {
        // A file that cannot be expanded or stamped: the plain path gives its error.
        return nesso_->Grep(request);
    }
    if (const auto found = std::ranges::find(kept_, *before, &Kept::key); found != kept_.end())
    {
        found->last_used = ++clock_;
        auto results = nesso_->RankPreparedGrep(found->state, request);
        found->bytes = found->state.ApproxBytes();
        const std::uint64_t generation = embedder_generation_;
        CheckEmbedder();
        if (generation == embedder_generation_)
        {
            Fit(&*found);
        }
        return results;
    }
    // A kept state of the same source set with other stamps can match no later call.
    std::erase_if(kept_,
                  [&before](const Kept &kept) -> bool
                  {
                      const Key &key = kept.key;
                      return key.files == before->files && key.json_field == before->json_field &&
                             key.json_field_explicit == before->json_field_explicit &&
                             key.archive_limits == before->archive_limits && key.filter == before->filter;
                  });

    auto prepared = Nesso::PrepareGrep(request);
    if (!prepared)
    {
        return std::unexpected(std::move(prepared.error()));
    }
    const std::optional<Key> after = KeyOf(request);
    const bool unchanged = after == before && std::ranges::equal(prepared->Files(), before->files) && !Racy(*before);
    auto results = nesso_->RankPreparedGrep(*prepared, request);
    const std::uint64_t generation = embedder_generation_;
    CheckEmbedder();
    if (!results || !unchanged || generation != embedder_generation_)
    {
        return results;
    }
    const std::uint64_t bytes = prepared->ApproxBytes();
    if (bytes > options_.max_bytes)
    {
        return results;
    }
    kept_.push_back(Kept{.key = *before, .state = std::move(*prepared), .bytes = bytes, .last_used = ++clock_});
    Fit(&kept_.back());
    return results;
}

} // namespace nesso::cli

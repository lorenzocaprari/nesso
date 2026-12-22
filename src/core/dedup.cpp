// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <core/dedup.hpp>
#include <core/heap_bytes.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <parser/template_mask.hpp>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nesso::core
{

auto DistinctIndex::Add(std::string_view text) -> std::uint32_t
{
    nesso::parser::MaskTemplateInto(text, key_);
    const auto found = ids_.find(std::string_view{key_});
    if (found != ids_.end())
    {
        const std::uint32_t entry_id = found->second;
        ++occurrences_[entry_id];
        return entry_id;
    }

    texts_.emplace_back(text);
    keys_.emplace_back(key_);
    const auto entry_id = static_cast<std::uint32_t>(occurrences_.size());
    ids_.emplace(keys_.back(), entry_id);
    occurrences_.push_back(1);
    pending_.emplace_back(texts_.back());
    return entry_id;
}

void DistinctIndex::Reserve(std::size_t lines) { occurrences_.reserve(lines); }

auto DistinctIndex::Pending() const noexcept -> std::span<const std::string> { return pending_; }

void DistinctIndex::ClearPending() noexcept { pending_.clear(); }

auto DistinctIndex::Text(std::uint32_t entry_id) const noexcept -> std::string_view { return texts_[entry_id]; }

auto DistinctIndex::Occurrences(std::uint32_t entry_id) const noexcept -> std::uint32_t
{
    return occurrences_[entry_id];
}

auto OccurrenceCounts(std::span<const std::string_view> texts) -> std::vector<std::uint32_t>
{
    DistinctIndex index;
    index.Reserve(texts.size());
    std::vector<std::uint32_t> ids;
    ids.reserve(texts.size());
    for (const std::string_view text : texts)
    {
        ids.push_back(index.Add(text));
    }

    std::vector<std::uint32_t> counts(texts.size());
    for (std::size_t line = 0; line < texts.size(); ++line)
    {
        counts[line] = index.Occurrences(ids[line]);
    }
    return counts;
}

auto DistinctIndex::ApproxBytes() const noexcept -> std::size_t
{
    std::size_t bytes = (texts_.size() + keys_.size() + pending_.capacity()) * sizeof(std::string);
    for (const std::deque<std::string> *strings : {&texts_, &keys_})
    {
        for (const std::string &text : *strings)
        {
            bytes += StringHeapBytes(text);
        }
    }
    for (const std::string &text : pending_)
    {
        bytes += StringHeapBytes(text);
    }
    // A node holds the entry and a next pointer; the bucket array holds a pointer per bucket.
    bytes += ids_.size() * (sizeof(decltype(ids_)::value_type) + (2 * sizeof(void *)));
    bytes += ids_.bucket_count() * sizeof(void *);
    return bytes + VectorHeapBytes(occurrences_) + StringHeapBytes(key_);
}

} // namespace nesso::core

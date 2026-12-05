// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0
// Licensed under the Apache License, Version 2.0. See LICENSE for details.

#include <core/embedding_cache.hpp>
#include <core/sha256.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <span>
#include <string>
#include <vector>

namespace
{

constexpr std::size_t NAMESPACE_OFFSET = 24;
constexpr std::size_t HEADER_CHECK_OFFSET = 56;

// The namespace a segment must name is taken from the fuzzed bytes, and the
// header check is written again over them, so mutations reach the entries.
// SegmentView::Parse still compares both.
auto NamespaceOf(std::span<const std::byte> bytes) -> nesso::core::Sha256Digest
{
    nesso::core::Sha256Digest name_space{};
    if (bytes.size() >= NAMESPACE_OFFSET + name_space.size())
    {
        std::ranges::transform(bytes.subspan(NAMESPACE_OFFSET, name_space.size()), name_space.begin(),
                               [](std::byte value) -> std::uint8_t { return std::to_integer<std::uint8_t>(value); });
    }
    return name_space;
}

void SealHeader(std::vector<std::byte> &bytes)
{
    if (bytes.size() < nesso::core::SEGMENT_HEADER_BYTES)
    {
        return;
    }
    const auto digest = nesso::core::ComputeSha256(std::span{bytes}.first(HEADER_CHECK_OFFSET));
    for (std::size_t index = 0; index < nesso::core::SEGMENT_CHECK_BYTES; ++index)
    {
        bytes[HEADER_CHECK_OFFSET + index] = static_cast<std::byte>(digest[index]);
    }
}

auto KeyAt(const nesso::core::SegmentView &view, std::uint64_t index) -> nesso::core::CacheKey
{
    nesso::core::CacheKey key{};
    std::ranges::transform(view.Entry(index).first<nesso::core::SEGMENT_KEY_BYTES>(), key.begin(),
                           [](std::byte value) -> std::uint8_t { return std::to_integer<std::uint8_t>(value); });
    return key;
}

} // namespace

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) -> int
{
    const std::span<const std::uint8_t> input{data, data == nullptr ? 0 : size};
    std::vector<std::byte> bytes(input.size());
    std::ranges::transform(input, bytes.begin(), [](std::uint8_t value) -> std::byte { return std::byte{value}; });
    SealHeader(bytes);
    const auto view = nesso::core::SegmentView::Parse(bytes, NamespaceOf(bytes));
    if (!view)
    {
        return 0;
    }
    volatile bool intact = view->Verify();
    std::array<float, nesso::core::CACHE_DIMENSIONS> out{};
    const std::uint64_t last = view->Count() - 1;
    for (const std::uint64_t index : {std::uint64_t{0}, last / 2, last})
    {
        intact = view->Find(KeyAt(*view, index), out) == nesso::core::SegmentFind::Hit && intact;
    }
    intact = view->Find(nesso::core::CacheKeyOf("fuzz"), out) == nesso::core::SegmentFind::Miss && intact;
    return 0;
}

// libFuzzer supplies main. The AFL++ CI job keeps this file-input entry point.
#ifndef NESSO_LIBFUZZER
auto main(int argc, char *argv[]) -> int
{
    if (argc < 2)
    {
        return 1;
    }
    std::ifstream in(argv[1], std::ios::binary);
    if (!in)
    {
        return 0;
    }
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return LLVMFuzzerTestOneInput(reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size());
}
#endif

// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef CORE_HEAP_BYTES_HPP
#define CORE_HEAP_BYTES_HPP

#include <cstddef>
#include <string>
#include <vector>

/// Estimates of the heap bytes a container owns, from its capacity. Allocator
/// overhead is left out. Used to bound what `nesso mcp` keeps (ADR 0026).
namespace nesso::core
{

/// Heap bytes of `text`: none while it fits the inline buffer, else its
/// capacity and the terminating null.
[[nodiscard]] inline auto StringHeapBytes(const std::string &text) noexcept -> std::size_t
{
    constexpr std::size_t inline_capacity = std::string{}.capacity();
    return text.capacity() > inline_capacity ? text.capacity() + 1 : 0;
}

/// Heap bytes of `items`' buffer, not of what its elements own.
template <typename T> [[nodiscard]] auto VectorHeapBytes(const std::vector<T> &items) noexcept -> std::size_t
{
    return items.capacity() * sizeof(T);
}

} // namespace nesso::core

#endif // CORE_HEAP_BYTES_HPP

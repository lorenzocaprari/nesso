// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <embed/session_policy.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <windows.h>

namespace
{

auto CoreRecord(KAFFINITY mask) -> SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX
{
    SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX info{};
    info.Relationship = RelationProcessorCore;
    info.Size = static_cast<DWORD>(sizeof(info));
    info.Processor.GroupCount = 1;
    info.Processor.GroupMask[0].Mask = mask;
    return info;
}

} // namespace

TEST_CASE("usable physical cores follow processor-core records and affinity", "[session_policy]")
{
    // Four cores, two logical processors each: bits 0-1, 2-3, 4-5, 6-7.
    const std::array records{CoreRecord(0b11), CoreRecord(0b1100), CoreRecord(0b110000), CoreRecord(0b11000000)};
    const std::span<const std::byte> bytes{reinterpret_cast<const std::byte *>(records.data()), sizeof(records)};
    CHECK(nesso::embed::CountUsablePhysicalCores(bytes, ~std::uint64_t{0}) == 4);
    CHECK(nesso::embed::CountUsablePhysicalCores(bytes, 0b1111) == 2);
    CHECK(nesso::embed::CountUsablePhysicalCores({}, ~std::uint64_t{0}) == 0);
}

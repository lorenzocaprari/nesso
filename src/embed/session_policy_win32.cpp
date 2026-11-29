// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <embed/session_policy.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <thread>
#include <vector>
#include <windows.h>

namespace nesso::embed
{

static auto AtLeastOne(size_t count) -> size_t { return count == 0 ? 1 : count; }

auto CountUsablePhysicalCores(std::span<const std::byte> processor_information_ex,
                              std::uint64_t process_affinity_mask) noexcept -> std::size_t
{
    std::size_t offset = 0;
    std::size_t cores = 0;
    while (offset < processor_information_ex.size())
    {
        if (processor_information_ex.size() - offset < sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX))
        {
            return 0;
        }
        const auto *raw = processor_information_ex.data() + offset;
        const auto *info = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *>(raw);
        if (info->Size < sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX) ||
            offset + info->Size > processor_information_ex.size())
        {
            return 0;
        }
        if (info->Relationship == RelationProcessorCore)
        {
            bool usable = false;
            const auto *masks = reinterpret_cast<const GROUP_AFFINITY *>(
                reinterpret_cast<const std::byte *>(info) +
                offsetof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Processor.GroupMask));
            for (WORD group = 0; group < info->Processor.GroupCount; ++group)
            {
                const auto mask_end = offsetof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Processor.GroupMask) +
                                      (static_cast<std::size_t>(group) + 1) * sizeof(GROUP_AFFINITY);
                if (mask_end > info->Size)
                {
                    return 0;
                }
                const auto mask = static_cast<std::uint64_t>(masks[group].Mask);
                if ((mask & process_affinity_mask) != 0)
                {
                    usable = true;
                    break;
                }
            }
            if (usable)
            {
                ++cores;
            }
        }
        offset += info->Size;
    }
    return cores;
}

static auto PhysicalCoreCount(size_t logical_fallback) -> size_t
{
    DWORD_PTR process_mask = 0;
    DWORD_PTR system_mask = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &process_mask, &system_mask) == 0)
    {
        return AtLeastOne(logical_fallback);
    }
    static_cast<void>(system_mask);

    DWORD bytes = 0;
    if (GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &bytes) != FALSE ||
        GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes == 0)
    {
        return AtLeastOne(logical_fallback);
    }
    const auto slots = (static_cast<std::size_t>(bytes) + sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX) - 1) /
                       sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX);
    std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX> storage(slots);
    if (GetLogicalProcessorInformationEx(RelationProcessorCore, storage.data(), &bytes) == FALSE)
    {
        return AtLeastOne(logical_fallback);
    }
    const auto *raw = reinterpret_cast<const std::byte *>(storage.data());
    const auto cores =
        CountUsablePhysicalCores(std::span<const std::byte>{raw, bytes}, static_cast<std::uint64_t>(process_mask));
    return cores == 0 ? AtLeastOne(logical_fallback) : cores;
}

auto ReadMachine(const MachineFsRoots & /*roots*/) -> MachineResources
{
    MachineResources machine;
    machine.logical_threads = AtLeastOne(std::thread::hardware_concurrency());
    machine.physical_cores = PhysicalCoreCount(machine.logical_threads);

    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status) != 0)
    {
        // Cap by both reusable RAM and remaining commit. A successful call that
        // reports 0 must not look like "unknown" (also 0); use 1 byte.
        const auto avail = (std::min)(status.ullAvailPhys, status.ullAvailPageFile);
        machine.memory_limit_bytes = avail == 0 ? 1 : static_cast<std::uintmax_t>(avail);
    }
    return machine;
}

} // namespace nesso::embed

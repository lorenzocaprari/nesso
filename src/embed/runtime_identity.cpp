// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <embed/runtime_identity.hpp>

#include <embed/amx_guard.hpp>

#include <onnxruntime_c_api.h>
#include <string>
#include <string_view>

namespace nesso::embed
{

auto TargetArchitecture() noexcept -> std::string_view
{
#ifdef __x86_64__
    return "x86_64";
#elifdef __aarch64__
    return "aarch64";
#else
    return {};
#endif
}

auto HostCpuFeatures() -> CpuFeatures
{
#ifdef __x86_64__
    // A bool under Clang and an int under GCC, so assign rather than
    // brace-initialize: nonzero means supported either way.
    CpuFeatures features;
    features.avx2 = __builtin_cpu_supports("avx2");
    features.avx512_vnni = __builtin_cpu_supports("avx512vnni");
    return features;
#else
    return {};
#endif
}

auto CpuClassToken(std::string_view arch, CpuFeatures features, bool amx_guard_in_effect) -> std::string
{
    if (arch == "aarch64")
    {
        return std::string{arch};
    }
    if (arch != "x86_64")
    {
        return {};
    }
    std::string token = "x86_64";
    if (features.avx512_vnni)
    {
        token = "avx512-vnni";
    }
    else if (features.avx2)
    {
        token = "avx2";
    }
    // A process that may use AMX must not share vectors with one that cannot.
    if (!amx_guard_in_effect)
    {
        token += "-amx";
    }
    return token;
}

auto EmbeddingCpuClass() -> std::string
{
    return CpuClassToken(TargetArchitecture(), HostCpuFeatures(), DenyAmxTiles());
}

auto RuntimeVersion() -> std::string
{
    const OrtApiBase *const base = OrtGetApiBase();
    const char *const version = base == nullptr ? nullptr : base->GetVersionString();
    return version == nullptr ? std::string{} : std::string{version};
}

} // namespace nesso::embed

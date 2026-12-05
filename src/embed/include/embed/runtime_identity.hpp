// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef EMBED_RUNTIME_IDENTITY_HPP
#define EMBED_RUNTIME_IDENTITY_HPP

#include <string>
#include <string_view>

namespace nesso::embed
{

/// The CPU features that select ONNX Runtime's x86 kernels (ADR 0016).
struct CpuFeatures
{
    bool avx2 = false;
    bool avx512_vnni = false;
};

/// `x86_64` or `aarch64` for the architecture this binary was built for, or
/// empty for any other.
[[nodiscard]] auto TargetArchitecture() noexcept -> std::string_view;

/// The features of the CPU this process runs on. All false off x86-64.
[[nodiscard]] auto HostCpuFeatures() -> CpuFeatures;

/// The instruction-set class of the embedding cache namespace: `aarch64`,
/// `avx512-vnni`, `avx2`, or `x86_64`, with `-amx` appended on x86-64 when the
/// AMX guard is not in effect. Empty for an unknown architecture, which keeps
/// the cache off.
[[nodiscard]] auto CpuClassToken(std::string_view arch, CpuFeatures features, bool amx_guard_in_effect) -> std::string;

/// `CpuClassToken` for this process.
[[nodiscard]] auto EmbeddingCpuClass() -> std::string;

/// The version string of the linked ONNX Runtime. Empty when the runtime
/// reports none.
[[nodiscard]] auto RuntimeVersion() -> std::string;

} // namespace nesso::embed

#endif // EMBED_RUNTIME_IDENTITY_HPP

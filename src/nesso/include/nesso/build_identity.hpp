// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_BUILD_IDENTITY_HPP
#define NESSO_BUILD_IDENTITY_HPP

#include <cstdio>
#include <string_view>

namespace nesso
{

/// The version this build reports (`VERSION_TEXT`). `0.0.0` when the build
/// defines none.
[[nodiscard]] auto BuildVersion() noexcept -> std::string_view;

/// SHA-256 of the files under `src/` when CMake configured this build, as 64
/// lowercase hex digits, or empty when it could not be computed.
[[nodiscard]] auto BuildSourceDigest() noexcept -> std::string_view;

/// True when `digest` can name a build: 64 lowercase hex digits. Otherwise
/// writes one warning line to `err`, since the embedding cache then stays off.
[[nodiscard]] auto CheckSourceDigest(std::string_view digest, std::FILE *err) -> bool;

} // namespace nesso

#endif // NESSO_BUILD_IDENTITY_HPP

// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <nesso/build_identity.hpp>

#include <core/cache_namespace.hpp>

#include "nesso_build_identity.hpp"

#include <cstdio>
#include <print>
#include <string_view>

namespace nesso
{

auto BuildVersion() noexcept -> std::string_view { return NESSO_BUILD_IDENTITY_VERSION; }

auto BuildSourceDigest() noexcept -> std::string_view { return NESSO_BUILD_SOURCE_DIGEST; }

auto CheckSourceDigest(std::string_view digest, std::FILE *err) -> bool
{
    if (nesso::core::IsSourceDigest(digest))
    {
        return true;
    }
    std::println(err, "Warning: this build has no source digest, so the embedding cache is off for this run.");
    return false;
}

} // namespace nesso

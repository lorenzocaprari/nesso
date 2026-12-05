// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <nesso/build_identity.hpp>
#include <nesso/nesso.hpp>
#include <nesso_detail.hpp>

#include <core/cache_namespace.hpp>
#include <core/corpus_index.hpp>
#include <core/embedding_cache.hpp>
#include <embed/embedder.hpp>
#include <embed/runtime_identity.hpp>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <utility>

namespace nesso::detail
{

auto HostCacheIdentity() -> nesso::core::CacheIdentity
{
    return nesso::core::CacheIdentity{.version = std::string{BuildVersion()},
                                      .source_digest = std::string{BuildSourceDigest()},
                                      .runtime_version = nesso::embed::RuntimeVersion(),
                                      .arch = std::string{nesso::embed::TargetArchitecture()},
                                      .cpu_class = nesso::embed::EmbeddingCpuClass(),
                                      .format = nesso::core::CACHE_FORMAT};
}

static auto EnvironmentValue(const char *name) -> std::string_view
{
    // getenv is not thread-safe. A command reads it once, before any worker
    // thread starts. NOLINTNEXTLINE(concurrency-mt-unsafe)
    const char *const value = std::getenv(name);
    return value == nullptr ? std::string_view{} : std::string_view{value};
}

static auto CacheRoot(const Config &config) -> std::filesystem::path
{
    if (!config.cache_dir.empty())
    {
        return config.cache_dir;
    }
    // An empty root makes the store report that it has no location.
    return nesso::core::ResolveCacheRoot(
               {.xdg_cache_home = EnvironmentValue("XDG_CACHE_HOME"), .home = EnvironmentValue("HOME")})
        .value_or(std::filesystem::path{});
}

auto OpenEmbeddingCache(const Config &config, const nesso::core::CacheIdentity &identity,
                        const nesso::core::CorpusPolicy &policy, std::FILE *err)
    -> std::optional<nesso::core::EmbeddingCache>
{
    if (!config.cache || !CheckSourceDigest(identity.source_digest, err))
    {
        return std::nullopt;
    }
    const auto dimensions = policy.find("dimensions");
    if (dimensions == policy.end() || dimensions->second != std::to_string(nesso::core::CACHE_DIMENSIONS))
    {
        std::println(err, "Warning: the embedding cache holds {}-dimension vectors only, so it is off for this run.",
                     nesso::core::CACHE_DIMENSIONS);
        return std::nullopt;
    }
    const auto name_space = nesso::core::CacheNamespaceDigest(identity, policy);
    if (!name_space)
    {
        std::println(err, "Warning: the build, runtime, or model identity is incomplete, so the embedding cache is "
                          "off for this run.");
        return std::nullopt;
    }
    auto cache = nesso::core::EmbeddingCache::Open({.root = CacheRoot(config),
                                                    .name_space = *name_space,
                                                    .max_segment_entries = nesso::core::MAX_SEGMENT_ENTRIES,
                                                    .max_bytes = config.cache_max_bytes,
                                                    .max_segments = nesso::core::MAX_SEGMENTS,
                                                    .stale_after = nesso::core::EmbeddingCacheOptions{}.stale_after,
                                                    .owner = std::nullopt,
                                                    .warnings = err});
    if (!cache)
    {
        return std::nullopt;
    }
    return std::move(*cache);
}

auto OpenCacheFor(const Config &config, const nesso::embed::Embedder &embedder, const LineCounts &counts,
                  std::FILE *err) -> std::optional<nesso::core::EmbeddingCache>
{
    if (!config.cache)
    {
        return std::nullopt;
    }
    const auto policy = MakeCorpusPolicy(embedder, counts);
    if (!policy)
    {
        std::println(err, "Warning: could not fingerprint the model, so the embedding cache is off for this run.");
        return std::nullopt;
    }
    return OpenEmbeddingCache(config, HostCacheIdentity(), *policy, err);
}

} // namespace nesso::detail

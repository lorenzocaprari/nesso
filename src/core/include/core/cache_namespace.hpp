// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef CORE_CACHE_NAMESPACE_HPP
#define CORE_CACHE_NAMESPACE_HPP

#include <core/corpus_index.hpp>
#include <core/sha256.hpp>

#include <array>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace nesso::core
{

/// Layout number of the embedding cache. It is the `v1` directory and the
/// `format=` field of every namespace (ADR 0020).
inline constexpr std::uint32_t CACHE_FORMAT = 1;

/// Corpus policy keys that can change a vector, in the order the namespace
/// record lists them.
inline constexpr std::array<std::string_view, 10> CACHE_NAMESPACE_POLICY_KEYS{
    "batch",        "dimensions", "embed.prefix", "embed.text",  "model.id", "model.quantization",
    "model.sha256", "tokens.max", "truncate",     "vocab.sha256"};

/// Corpus policy keys that do not change a vector (ADR 0020).
inline constexpr std::array<std::string_view, 4> CACHE_EXCLUDED_POLICY_KEYS{"bm25", "dedup", "lexical.terms", "mask"};

/// How a `grep` or `index` option relates to a cached vector.
enum class OptionRole : std::uint8_t
{
    /// Changes the namespace, through a policy key.
    Namespace,
    /// Changes which text is read. Only a per-source store would key on it.
    Keyed,
    /// Changes only what is printed or where it goes.
    Display
};

struct OptionClass
{
    std::string_view name;
    OptionRole role = OptionRole::Display;
};

/// Every option of `grep` and `index`, by its long name (positionals by their
/// name). A new option must be added here; a unit test lists the parser's.
inline constexpr std::array<OptionClass, 24> CACHE_OPTION_ROLES{{
    {.name = "--model-dir", .role = OptionRole::Namespace},
    {.name = "files", .role = OptionRole::Keyed},
    {.name = "--json-field", .role = OptionRole::Keyed},
    {.name = "--archive-max-entry-bytes", .role = OptionRole::Keyed},
    {.name = "--archive-max-bytes", .role = OptionRole::Keyed},
    {.name = "--archive-max-entries", .role = OptionRole::Keyed},
    {.name = "--archive-max-ratio", .role = OptionRole::Keyed},
    {.name = "query", .role = OptionRole::Display},
    {.name = "--output", .role = OptionRole::Display},
    {.name = "--top-k", .role = OptionRole::Display},
    {.name = "--no-progress", .role = OptionRole::Display},
    {.name = "--json", .role = OptionRole::Display},
    {.name = "--group", .role = OptionRole::Display},
    {.name = "--trace", .role = OptionRole::Display},
    {.name = "--host", .role = OptionRole::Display},
    {.name = "--level", .role = OptionRole::Display},
    {.name = "--service", .role = OptionRole::Display},
    {.name = "--privacy", .role = OptionRole::Display},
    {.name = "--reveal-values", .role = OptionRole::Display},
    {.name = "--provisional", .role = OptionRole::Display},
    {.name = "--mode", .role = OptionRole::Display},
    {.name = "--threads", .role = OptionRole::Display},
    {.name = "--cache", .role = OptionRole::Display},
    {.name = "--cache-max-bytes", .role = OptionRole::Display},
}};

/// Build and host facts that enter the namespace next to the policy.
struct CacheIdentity
{
    /// `VERSION_TEXT` of the build.
    std::string version;
    /// SHA-256 of the files under `src/`, 64 lowercase hex digits.
    std::string source_digest;
    /// ONNX Runtime version string.
    std::string runtime_version;
    /// `x86_64` or `aarch64`.
    std::string arch;
    /// Instruction-set class that selects the kernels (ADR 0016).
    std::string cpu_class;
    std::uint32_t format = CACHE_FORMAT;
};

enum class NamespaceError : std::uint8_t
{
    BadSourceDigest,
    MissingIdentityField,
    MissingPolicyKey,
    UnknownPolicyKey
};

/// True when `digest` is 64 lowercase hex digits.
[[nodiscard]] auto IsSourceDigest(std::string_view digest) noexcept -> bool;

/// The canonical namespace record: `key=value` lines in a fixed order, each
/// ending in a newline. A policy key in neither list, a missing namespace key,
/// an empty identity field, a value with a newline, or a malformed source
/// digest is an error, so the cache is not used.
[[nodiscard]] auto CacheNamespaceRecord(const CacheIdentity &identity, const CorpusPolicy &policy)
    -> std::expected<std::string, NamespaceError>;

/// SHA-256 of `CacheNamespaceRecord`.
[[nodiscard]] auto CacheNamespaceDigest(const CacheIdentity &identity, const CorpusPolicy &policy)
    -> std::expected<Sha256Digest, NamespaceError>;

} // namespace nesso::core

#endif // CORE_CACHE_NAMESPACE_HPP

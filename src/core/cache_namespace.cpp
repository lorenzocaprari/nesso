// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <core/cache_namespace.hpp>

#include <core/corpus_index.hpp>
#include <core/sha256.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <format>
#include <span>
#include <string>
#include <string_view>

namespace nesso::core
{

auto IsSourceDigest(std::string_view digest) noexcept -> bool
{
    constexpr std::size_t hex_digits = 64;
    return digest.size() == hex_digits &&
           std::ranges::all_of(digest, [](char digit) -> bool
                               { return (digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f'); });
}

// A value must fit on its line, or two different records could print alike.
static auto UsableValue(std::string_view value) -> bool { return !value.empty() && !value.contains('\n'); }

static auto Listed(std::span<const std::string_view> keys, std::string_view key) -> bool
{
    return std::ranges::find(keys, key) != keys.end();
}

static auto IdentityLines(const CacheIdentity &identity) -> std::expected<std::string, NamespaceError>
{
    if (!IsSourceDigest(identity.source_digest))
    {
        return std::unexpected(NamespaceError::BadSourceDigest);
    }
    const std::array<std::string_view, 4> fields{identity.version, identity.runtime_version, identity.arch,
                                                 identity.cpu_class};
    if (!std::ranges::all_of(fields, UsableValue))
    {
        return std::unexpected(NamespaceError::MissingIdentityField);
    }
    return std::format("format={}\nversion={}\nsrc={}\nort={}\narch={}\ncpu={}\n", identity.format, identity.version,
                       identity.source_digest, identity.runtime_version, identity.arch, identity.cpu_class);
}

auto CacheNamespaceRecord(const CacheIdentity &identity, const CorpusPolicy &policy)
    -> std::expected<std::string, NamespaceError>
{
    for (const auto &[key, value] : policy)
    {
        if (!Listed(CACHE_NAMESPACE_POLICY_KEYS, key) && !Listed(CACHE_EXCLUDED_POLICY_KEYS, key))
        {
            return std::unexpected(NamespaceError::UnknownPolicyKey);
        }
    }
    auto record = IdentityLines(identity);
    if (!record)
    {
        return record;
    }
    for (const std::string_view key : CACHE_NAMESPACE_POLICY_KEYS)
    {
        const auto found = policy.find(key);
        if (found == policy.end() || !UsableValue(found->second))
        {
            return std::unexpected(NamespaceError::MissingPolicyKey);
        }
        *record += std::format("{}={}\n", key, found->second);
    }
    return record;
}

auto CacheNamespaceDigest(const CacheIdentity &identity, const CorpusPolicy &policy)
    -> std::expected<Sha256Digest, NamespaceError>
{
    const auto record = CacheNamespaceRecord(identity, policy);
    if (!record)
    {
        return std::unexpected(record.error());
    }
    return ComputeSha256(std::as_bytes(std::span{*record}));
}

} // namespace nesso::core

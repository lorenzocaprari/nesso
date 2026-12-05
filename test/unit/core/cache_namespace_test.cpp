// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <core/cache_namespace.hpp>
#include <core/corpus_index.hpp>
#include <core/sha256.hpp>

#include <algorithm>
#include <initializer_list>
#include <set>
#include <string>
#include <string_view>

namespace
{

auto SampleIdentity() -> nesso::core::CacheIdentity
{
    return {.version = "0.4.0+g0123456789ab",
            .source_digest = std::string(64, 'c'),
            .runtime_version = "1.18.1",
            .arch = "x86_64",
            .cpu_class = "avx2",
            .format = nesso::core::CACHE_FORMAT};
}

auto SamplePolicy() -> nesso::core::CorpusPolicy
{
    return {{"batch", "window:1024,max:32,tokens:1024,order:length-then-input,run:single"},
            {"bm25", "bm25-v1"},
            {"dedup", "masked-v1"},
            {"dimensions", "384"},
            {"embed.prefix", "none"},
            {"embed.text", "header-v1"},
            {"lexical.terms", "terms-v1"},
            {"mask", "mask-v1"},
            {"model.id", "sentence-transformers/all-MiniLM-L6-v2"},
            {"model.quantization", "int8"},
            {"model.sha256", std::string(64, 'a')},
            {"tokens.max", "256"},
            {"truncate", "4096-codepoints"},
            {"vocab.sha256", std::string(64, 'b')}};
}

auto Digest(const nesso::core::CacheIdentity &identity, const nesso::core::CorpusPolicy &policy) -> std::string
{
    const auto digest = nesso::core::CacheNamespaceDigest(identity, policy);
    REQUIRE(digest);
    return nesso::core::HexSha256(*digest);
}

} // namespace

TEST_CASE("the namespace record lists the identity, then the policy keys, in a fixed order", "[cache]")
{
    const auto record = nesso::core::CacheNamespaceRecord(SampleIdentity(), SamplePolicy());
    REQUIRE(record);
    const std::string expected = "format=1\n"
                                 "version=0.4.0+g0123456789ab\n"
                                 "src=" +
                                 std::string(64, 'c') +
                                 "\n"
                                 "ort=1.18.1\n"
                                 "arch=x86_64\n"
                                 "cpu=avx2\n"
                                 "batch=window:1024,max:32,tokens:1024,order:length-then-input,run:single\n"
                                 "dimensions=384\n"
                                 "embed.prefix=none\n"
                                 "embed.text=header-v1\n"
                                 "model.id=sentence-transformers/all-MiniLM-L6-v2\n"
                                 "model.quantization=int8\n"
                                 "model.sha256=" +
                                 std::string(64, 'a') +
                                 "\n"
                                 "tokens.max=256\n"
                                 "truncate=4096-codepoints\n"
                                 "vocab.sha256=" +
                                 std::string(64, 'b') + "\n";
    CHECK(*record == expected);
    CHECK(Digest(SampleIdentity(), SamplePolicy()) == Digest(SampleIdentity(), SamplePolicy()));
}

TEST_CASE("changing any namespace field changes the namespace", "[cache]")
{
    const std::string base = Digest(SampleIdentity(), SamplePolicy());
    std::set<std::string> seen{base};

    for (const std::string_view key : nesso::core::CACHE_NAMESPACE_POLICY_KEYS)
    {
        INFO(key);
        auto policy = SamplePolicy();
        policy.find(key)->second += "-changed";
        CHECK(seen.insert(Digest(SampleIdentity(), policy)).second);
    }

    auto identity = SampleIdentity();
    identity.version = "0.4.1";
    CHECK(seen.insert(Digest(identity, SamplePolicy())).second);
    identity = SampleIdentity();
    identity.source_digest = std::string(64, 'd');
    CHECK(seen.insert(Digest(identity, SamplePolicy())).second);
    identity = SampleIdentity();
    identity.runtime_version = "1.18.2";
    CHECK(seen.insert(Digest(identity, SamplePolicy())).second);
    identity = SampleIdentity();
    identity.arch = "aarch64";
    CHECK(seen.insert(Digest(identity, SamplePolicy())).second);
    identity = SampleIdentity();
    identity.cpu_class = "avx512-vnni";
    CHECK(seen.insert(Digest(identity, SamplePolicy())).second);
    identity = SampleIdentity();
    identity.format = nesso::core::CACHE_FORMAT + 1;
    CHECK(seen.insert(Digest(identity, SamplePolicy())).second);
}

TEST_CASE("excluded policy keys do not change the namespace", "[cache]")
{
    const std::string base = Digest(SampleIdentity(), SamplePolicy());
    for (const std::string_view key : nesso::core::CACHE_EXCLUDED_POLICY_KEYS)
    {
        INFO(key);
        auto changed = SamplePolicy();
        changed.find(key)->second += "-changed";
        CHECK(Digest(SampleIdentity(), changed) == base);
        auto removed = SamplePolicy();
        removed.erase(removed.find(key));
        CHECK(Digest(SampleIdentity(), removed) == base);
    }
}

TEST_CASE("the two policy key lists do not overlap", "[cache]")
{
    for (const std::string_view key : nesso::core::CACHE_EXCLUDED_POLICY_KEYS)
    {
        CHECK(std::ranges::find(nesso::core::CACHE_NAMESPACE_POLICY_KEYS, key) ==
              nesso::core::CACHE_NAMESPACE_POLICY_KEYS.end());
    }
}

TEST_CASE("an unknown or missing policy key gives no namespace", "[cache]")
{
    auto unknown = SamplePolicy();
    unknown.emplace("model.revision", "2");
    CHECK(nesso::core::CacheNamespaceDigest(SampleIdentity(), unknown).error() ==
          nesso::core::NamespaceError::UnknownPolicyKey);

    for (const std::string_view key : nesso::core::CACHE_NAMESPACE_POLICY_KEYS)
    {
        INFO(key);
        auto missing = SamplePolicy();
        missing.erase(missing.find(key));
        CHECK(nesso::core::CacheNamespaceRecord(SampleIdentity(), missing).error() ==
              nesso::core::NamespaceError::MissingPolicyKey);
        auto empty = SamplePolicy();
        empty.find(key)->second.clear();
        CHECK(nesso::core::CacheNamespaceRecord(SampleIdentity(), empty).error() ==
              nesso::core::NamespaceError::MissingPolicyKey);
    }

    auto newline = SamplePolicy();
    newline.find("model.id")->second = "a\nb";
    CHECK(nesso::core::CacheNamespaceRecord(SampleIdentity(), newline).error() ==
          nesso::core::NamespaceError::MissingPolicyKey);
}

TEST_CASE("a malformed source digest or an empty identity field gives no namespace", "[cache]")
{
    for (const std::string &digest :
         {std::string{}, std::string(63, 'a'), std::string(65, 'a'), std::string(64, 'A'), std::string(63, 'a') + "g"})
    {
        INFO(digest);
        auto identity = SampleIdentity();
        identity.source_digest = digest;
        CHECK_FALSE(nesso::core::IsSourceDigest(digest));
        CHECK(nesso::core::CacheNamespaceDigest(identity, SamplePolicy()).error() ==
              nesso::core::NamespaceError::BadSourceDigest);
    }
    CHECK(nesso::core::IsSourceDigest("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"));

    auto identity = SampleIdentity();
    identity.version.clear();
    CHECK(nesso::core::CacheNamespaceRecord(identity, SamplePolicy()).error() ==
          nesso::core::NamespaceError::MissingIdentityField);
    identity = SampleIdentity();
    identity.runtime_version.clear();
    CHECK(nesso::core::CacheNamespaceRecord(identity, SamplePolicy()).error() ==
          nesso::core::NamespaceError::MissingIdentityField);
    identity = SampleIdentity();
    identity.arch.clear();
    CHECK(nesso::core::CacheNamespaceRecord(identity, SamplePolicy()).error() ==
          nesso::core::NamespaceError::MissingIdentityField);
    identity = SampleIdentity();
    identity.cpu_class = "avx2\n";
    CHECK(nesso::core::CacheNamespaceRecord(identity, SamplePolicy()).error() ==
          nesso::core::NamespaceError::MissingIdentityField);
}

TEST_CASE("every option is classified once", "[cache]")
{
    std::set<std::string_view> names;
    for (const nesso::core::OptionClass &option : nesso::core::CACHE_OPTION_ROLES)
    {
        CHECK(names.insert(option.name).second);
    }
    const auto role_of = [](std::string_view name) -> nesso::core::OptionRole
    {
        const auto *const found =
            std::ranges::find(nesso::core::CACHE_OPTION_ROLES, name, &nesso::core::OptionClass::name);
        REQUIRE(found != nesso::core::CACHE_OPTION_ROLES.end());
        return found->role;
    };
    CHECK(role_of("--model-dir") == nesso::core::OptionRole::Namespace);
    CHECK(role_of("--json-field") == nesso::core::OptionRole::Keyed);
    CHECK(role_of("--archive-max-ratio") == nesso::core::OptionRole::Keyed);
    CHECK(role_of("--host") == nesso::core::OptionRole::Display);
    CHECK(role_of("--level") == nesso::core::OptionRole::Display);
    CHECK(role_of("--service") == nesso::core::OptionRole::Display);
    CHECK(role_of("--threads") == nesso::core::OptionRole::Display);
}

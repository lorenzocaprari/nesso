// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <cli/cli_parser.hpp>
#include <core/cache_namespace.hpp>
#include <core/corpus_index.hpp>
#include <embed/embed_types.hpp>
#include <embed/embedder.hpp>
#include <nesso/nesso.hpp>

#include "test_embedder_identity.hpp"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace
{

class FixedEmbedder final : public nesso::embed::Embedder
{
  public:
    FixedEmbedder() = default;

    [[nodiscard]] auto sessions() const noexcept -> size_t override { return 1; }

    [[nodiscard]] auto identity() const
        -> std::expected<nesso::embed::EmbedderIdentity, nesso::embed::EmbedError> override
    {
        return TestEmbedderIdentity();
    }

    [[nodiscard]] auto embed(std::string_view /*text*/) const
        -> std::expected<std::vector<float>, nesso::embed::EmbedError> override
    {
        return std::vector<float>{1.F, 0.F, 0.F, 0.F};
    }

    [[nodiscard]] auto EmbedBatch(std::span<const std::string> texts, ProgressCallback /*progress*/) const
        -> std::expected<std::vector<std::vector<float>>, nesso::embed::EmbedError> override
    {
        return std::vector<std::vector<float>>(texts.size(), std::vector<float>{0.F, 1.F, 0.F, 0.F});
    }
};

auto Classified(std::string_view key) -> bool
{
    return std::ranges::find(nesso::core::CACHE_NAMESPACE_POLICY_KEYS, key) !=
               nesso::core::CACHE_NAMESPACE_POLICY_KEYS.end() ||
           std::ranges::find(nesso::core::CACHE_EXCLUDED_POLICY_KEYS, key) !=
               nesso::core::CACHE_EXCLUDED_POLICY_KEYS.end();
}

} // namespace

TEST_CASE("every key index writes into the policy is classified for the cache", "[cache]")
{
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / ("nesso_cache_keys_" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    {
        std::ofstream input(dir / "app.log");
        input << "database connection refused\n";
    }
    const nesso::Nesso nesso{nesso::Config{}, std::make_unique<FixedEmbedder>()};
    REQUIRE(nesso.Index({.files = {dir / "app.log"}, .output = dir / "corpus.nesso"}));
    const auto mapped = nesso::core::MapCorpusFile(dir / "corpus.nesso");
    REQUIRE(mapped);
    const nesso::core::CorpusPolicy &policy = mapped->corpus.Policy();
    for (const auto &[key, value] : policy)
    {
        INFO(key);
        CHECK(Classified(key));
    }
    for (const std::string_view key : nesso::core::CACHE_NAMESPACE_POLICY_KEYS)
    {
        INFO(key);
        CHECK(policy.contains(key));
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("every grep and index option is classified for the cache", "[cache]")
{
    for (const std::string_view subcommand : {std::string_view{"grep"}, std::string_view{"index"}})
    {
        const std::vector<std::string> names = nesso::cli::SubcommandOptionNames(subcommand);
        REQUIRE_FALSE(names.empty());
        for (const std::string &name : names)
        {
            INFO(subcommand << ' ' << name);
            CHECK(std::ranges::find(nesso::core::CACHE_OPTION_ROLES, std::string_view{name},
                                    &nesso::core::OptionClass::name) != nesso::core::CACHE_OPTION_ROLES.end());
        }
    }
    CHECK(nesso::cli::SubcommandOptionNames("search").empty());
}

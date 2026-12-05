// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <core/cache_namespace.hpp>
#include <nesso/build_identity.hpp>

#include <cstdio>
#include <initializer_list>
#include <string>
#include <string_view>

namespace
{

// Runs CheckSourceDigest with a temporary file as stderr and returns what it
// wrote.
auto CheckedOutput(std::string_view digest, bool &usable) -> std::string
{
    std::FILE *const err = std::tmpfile();
    REQUIRE(err != nullptr);
    usable = nesso::CheckSourceDigest(digest, err);
    std::string text;
    std::rewind(err);
    for (int byte = std::fgetc(err); byte != EOF; byte = std::fgetc(err))
    {
        text.push_back(static_cast<char>(byte));
    }
    static_cast<void>(std::fclose(err));
    return text;
}

auto LineCount(std::string_view text) -> size_t
{
    size_t lines = 0;
    for (const char byte : text)
    {
        lines += byte == '\n' ? 1U : 0U;
    }
    return lines;
}

} // namespace

TEST_CASE("this build has a source digest and a version", "[cache]")
{
    CHECK(nesso::core::IsSourceDigest(nesso::BuildSourceDigest()));
    CHECK_FALSE(nesso::BuildVersion().empty());
}

TEST_CASE("a 64-hex source digest is accepted without a warning", "[cache]")
{
    bool usable = false;
    const std::string output = CheckedOutput(std::string(64, 'e'), usable);
    CHECK(usable);
    CHECK(output.empty());
}

TEST_CASE("an empty, short, or non-hex source digest turns the cache off with one line", "[cache]")
{
    for (const std::string &digest :
         {std::string{}, std::string(12, 'a'), std::string(64, 'G'), std::string(63, 'a') + "X"})
    {
        INFO(digest);
        bool usable = true;
        const std::string output = CheckedOutput(digest, usable);
        CHECK_FALSE(usable);
        CHECK(LineCount(output) == 1);
        CHECK(output.starts_with("Warning: "));
    }
}

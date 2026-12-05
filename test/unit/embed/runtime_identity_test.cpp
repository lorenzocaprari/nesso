// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <embed/runtime_identity.hpp>

#include <string>

using nesso::embed::CpuClassToken;
using nesso::embed::CpuFeatures;

TEST_CASE("the CPU class names the kernel family", "[cache][embed]")
{
    CHECK(CpuClassToken("aarch64", {}, true) == "aarch64");
    CHECK(CpuClassToken("aarch64", {.avx2 = true, .avx512_vnni = true}, false) == "aarch64");
    CHECK(CpuClassToken("x86_64", {.avx2 = true, .avx512_vnni = true}, true) == "avx512-vnni");
    CHECK(CpuClassToken("x86_64", {.avx2 = true, .avx512_vnni = false}, true) == "avx2");
    CHECK(CpuClassToken("x86_64", {}, true) == "x86_64");
    CHECK(CpuClassToken("riscv64", {.avx2 = true, .avx512_vnni = false}, true).empty());
    CHECK(CpuClassToken("", {}, true).empty());
}

TEST_CASE("a process the AMX guard does not cover has its own CPU class", "[cache][embed]")
{
    CHECK(CpuClassToken("x86_64", {.avx2 = true, .avx512_vnni = true}, false) == "avx512-vnni-amx");
    CHECK(CpuClassToken("x86_64", {.avx2 = true, .avx512_vnni = false}, false) == "avx2-amx");
    CHECK(CpuClassToken("x86_64", {}, false) == "x86_64-amx");
}

TEST_CASE("this host has a stable CPU class and runtime version", "[cache][embed]")
{
    const std::string cpu = nesso::embed::EmbeddingCpuClass();
    CHECK_FALSE(cpu.empty());
    CHECK(cpu == nesso::embed::EmbeddingCpuClass());
    CHECK_FALSE(nesso::embed::TargetArchitecture().empty());
    if (nesso::embed::TargetArchitecture() == "x86_64")
    {
        const CpuFeatures features = nesso::embed::HostCpuFeatures();
        CHECK((features.avx2 || !features.avx512_vnni || cpu.starts_with("avx512-vnni")));
    }
    const std::string version = nesso::embed::RuntimeVersion();
    REQUIRE_FALSE(version.empty());
    CHECK((version.front() >= '0' && version.front() <= '9'));
    CHECK(version == nesso::embed::RuntimeVersion());
}

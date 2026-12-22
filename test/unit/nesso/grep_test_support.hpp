// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

// Helpers for the tests that compare a prepared grep with a fresh one: a
// scratch directory, a counting embedder, and a fingerprint of every field a
// renderer reads.

#ifndef NESSO_TEST_GREP_TEST_SUPPORT_HPP
#define NESSO_TEST_GREP_TEST_SUPPORT_HPP

#include <catch2/catch_all.hpp>
#include <embed/embedder.hpp>
#include <nesso/nesso.hpp>

#include "test_embedder_identity.hpp"

#include <unistd.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nesso_test
{

class TempDir
{
  public:
    explicit TempDir(const std::string &name)
        : path_(std::filesystem::temp_directory_path() / (name + "_" + std::to_string(getpid())))
    {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }
    TempDir(const TempDir &) = delete;
    auto operator=(const TempDir &) -> TempDir & = delete;
    TempDir(TempDir &&) = delete;
    auto operator=(TempDir &&) -> TempDir & = delete;
    ~TempDir() { std::filesystem::remove_all(path_); }

    [[nodiscard]] auto Path() const -> const std::filesystem::path & { return path_; }

  private:
    std::filesystem::path path_;
};

inline void WriteFile(const std::filesystem::path &path, std::string_view text)
{
    std::ofstream output(path);
    REQUIRE(output);
    output << text;
    REQUIRE(output);
}

// A vector per text from a hash of its bytes, so texts score apart, and the
// same text always gets the same vector. Counts the texts it embeds.
class HashEmbedder final : public nesso::embed::Embedder
{
  public:
    explicit HashEmbedder(std::size_t *batch_texts) noexcept : batch_texts_(batch_texts) {}

    [[nodiscard]] auto sessions() const noexcept -> size_t override { return 1; }

    [[nodiscard]] auto identity() const
        -> std::expected<nesso::embed::EmbedderIdentity, nesso::embed::EmbedError> override
    {
        return TestEmbedderIdentity();
    }

    [[nodiscard]] auto embed(std::string_view text) const
        -> std::expected<std::vector<float>, nesso::embed::EmbedError> override
    {
        return Vector(text);
    }

    [[nodiscard]] auto EmbedBatch(std::span<const std::string> texts, ProgressCallback) const
        -> std::expected<std::vector<std::vector<float>>, nesso::embed::EmbedError> override
    {
        *batch_texts_ += texts.size();
        std::vector<std::vector<float>> vectors;
        vectors.reserve(texts.size());
        for (const std::string &text : texts)
        {
            vectors.push_back(Vector(text));
        }
        return vectors;
    }

  private:
    static auto Vector(std::string_view text) -> std::vector<float>
    {
        constexpr std::size_t dims = 8;
        std::vector<float> vector(dims, 0.0F);
        std::uint64_t hash = 1469598103934665603ULL;
        for (const char byte : text)
        {
            hash = (hash ^ static_cast<unsigned char>(byte)) * 1099511628211ULL;
            vector[hash % dims] += static_cast<float>((hash >> 20U) % 1000U) / 1000.0F;
        }
        return vector;
    }

    std::size_t *batch_texts_;
};

inline void Bits(std::string &out, float value) { out += std::to_string(std::bit_cast<std::uint32_t>(value)) + ','; }

// Every field a renderer can read, floats by their bits.
inline auto Fingerprint(const nesso::TextResults &results) -> std::string
{
    std::string out;
    for (const nesso::TextMatch &match : results.matches)
    {
        out += match.source + '|' + std::to_string(match.line) + '|';
        Bits(out, match.score);
        out += match.text + '|' + std::to_string(static_cast<int>(match.array_element)) + '|' +
               std::to_string(match.occurrences) + '|' + std::to_string(match.repeats) + '|';
        for (const std::uint64_t line : match.also_lines)
        {
            out += std::to_string(line) + ',';
        }
        out += '|' + match.mode + '|';
        out += match.dense ? std::to_string(std::bit_cast<std::uint32_t>(*match.dense)) : "-";
        out += '|';
        out += match.lexical ? std::to_string(std::bit_cast<std::uint32_t>(*match.lexical)) : "-";
        out += '|' + match.trace_id + '|' + match.span_id + '\n';
    }
    out += "counts " + std::to_string(results.skipped_lines) + ',' + std::to_string(results.empty_lines) + ',' +
           std::to_string(results.malformed_lines) + ',' + std::to_string(results.missing_field_lines) + ',' +
           std::to_string(results.truncated_lines) + ',' + std::to_string(results.binary_entries) + ',' +
           results.json_field + ',' + std::to_string(static_cast<int>(results.multiple_sources)) + ',' +
           std::to_string(results.stale_sources.size()) + ',' + std::to_string(results.bundle_skips.size()) + ',' +
           std::to_string(static_cast<int>(results.policy_mismatch)) + ',' +
           std::to_string(static_cast<int>(results.lexical_fallback)) + ',' +
           std::to_string(static_cast<int>(results.grouped)) + '\n';
    out += "filter " + std::to_string(static_cast<int>(results.filter.active)) + ',' +
           std::to_string(results.filter.total) + ',' + std::to_string(results.filter.kept) + ',' +
           std::to_string(results.filter.unverified) + '\n';
    if (results.trace)
    {
        out += "trace " + std::to_string(results.trace->lines_without_trace) + '\n';
        for (const nesso::FollowedTrace &trace : results.trace->traces)
        {
            out += trace.trace_id + ' ' + std::to_string(trace.rank) + ' ' + std::to_string(trace.sources) + ' ' +
                   std::to_string(trace.untimed) + ' ' + std::to_string(trace.unverified) + '\n';
            for (const nesso::TraceRow &row : trace.rows)
            {
                out += "  " + row.source + ':' + std::to_string(row.line) + ':' +
                       std::to_string(static_cast<int>(row.array_element)) + ':' + row.span_id + ':' + row.text + '\n';
            }
        }
        for (const nesso::UnfollowedHit &hit : results.trace->unfollowed)
        {
            out += "unfollowed " + std::to_string(hit.rank) + ' ' + std::to_string(static_cast<int>(hit.unavailable)) +
                   '\n';
        }
    }
    return out;
}

inline auto Outcome(const std::expected<nesso::TextResults, nesso::Error> &result) -> std::string
{
    if (!result)
    {
        return "error " + std::to_string(static_cast<int>(result.error().kind)) + ' ' +
               std::to_string(static_cast<int>(result.error().cause));
    }
    return Fingerprint(*result);
}

} // namespace nesso_test

#endif // NESSO_TEST_GREP_TEST_SUPPORT_HPP

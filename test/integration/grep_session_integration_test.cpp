// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

// With the real model: a `grep` session drops its kept states when the
// embedder is replaced, as after a `search` that loaded a single session
// (ADR 0026), and its answers still equal a fresh grep.

#include <catch2/catch_all.hpp>
#include <cli/grep_session.hpp>
#include <nesso/nesso.hpp>

#include <unistd.h>

#include <bit>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef NESSO_MODELS_DIR
#error "NESSO_MODELS_DIR must be defined"
#endif

namespace
{

auto ModelDirOrSkip() -> std::filesystem::path
{
    const std::filesystem::path model_dir{NESSO_MODELS_DIR};
    if (std::filesystem::is_regular_file(model_dir / "model.onnx") &&
        std::filesystem::is_regular_file(model_dir / "vocab.txt"))
    {
        return model_dir;
    }
#ifdef NESSO_REQUIRE_MODEL
    FAIL("models/ not present; run scripts/fetch-model");
#else
    SKIP("models/ not present; run scripts/fetch-model");
#endif
    return {};
}

// Source, line and score bits of each match, or the error kind.
auto Rows(const std::expected<nesso::TextResults, nesso::Error> &results) -> std::string
{
    if (!results)
    {
        return "error " + std::to_string(static_cast<int>(results.error().kind));
    }
    std::string out;
    for (const nesso::TextMatch &match : results->matches)
    {
        out += match.source + ':' + std::to_string(match.line) + ':' +
               std::to_string(std::bit_cast<std::uint32_t>(match.score)) + ':' + match.text + '\n';
    }
    return out;
}

} // namespace

TEST_CASE("replacing the embedder drops the kept grep states", "[grep][session][integration]")
{
    const std::filesystem::path model_dir = ModelDirOrSkip();
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / ("nesso_grep_session_it_" + std::to_string(::getpid()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::filesystem::path log = dir / "app.log";
    {
        std::ofstream output(log);
        output << "disk full on node 7\nblk_-1608999687919862906 payment declined for order 12\nconnection reset by "
                  "peer\n";
    }
    nesso::Config config;
    config.model_dir = model_dir;
    config.threads = 1;
    const std::filesystem::path corpus = dir / "corpus.nesso";
    {
        const nesso::Nesso indexer{config};
        REQUIRE(indexer.Index(nesso::IndexRequest{.files = {log}, .output = corpus, .progress = false}));
    }

    const nesso::Nesso nesso{config};
    nesso::cli::GrepSession session{nesso, nesso::cli::GrepSessionOptions{.max_bytes = std::uint64_t{1} << 30U,
                                                                          .racy_margin = std::chrono::nanoseconds{0}}};
    nesso::GrepRequest request;
    request.query = "storage is out of space";
    request.files = {log};
    request.json = true;
    request.progress = false;
    request.mode = nesso::SearchMode::Hybrid;
    request.collapse = true;
    const std::string fresh = Rows(nesso::Nesso{config}.Grep(request));

    // A search that runs first loads a single session. A first load is not a replacement.
    REQUIRE(nesso.Search(nesso::SearchRequest{.query = "disk", .index = corpus, .top_k = 1, .json = true}));
    CHECK(nesso.EmbedderGeneration() == 0);

    // An identifier query with a BM25 hit loads no model, so its state is kept
    // while the single session is the embedder.
    nesso::GrepRequest identifier = request;
    identifier.query = "blk_-1608999687919862906";
    identifier.mode = nesso::SearchMode::Auto;
    REQUIRE(Rows(session.Grep(identifier)) == Rows(nesso::Nesso{config}.Grep(identifier)));
    CHECK(nesso.EmbedderGeneration() == 0);
    CHECK(session.KeptStates() == 1);

    // A hybrid grep over the same files ranks from that state, and replaces the
    // single session with the full pool: every kept state goes.
    CHECK(Rows(session.Grep(request)) == fresh);
    CHECK(nesso.EmbedderGeneration() == 1);
    CHECK(session.KeptStates() == 0);

    // The next grep is kept again, and a later one ranks from it.
    CHECK(Rows(session.Grep(request)) == fresh);
    CHECK(session.KeptStates() == 1);
    CHECK(Rows(session.Grep(request)) == fresh);
    CHECK(session.KeptStates() == 1);
    CHECK(nesso.EmbedderGeneration() == 1);

    std::filesystem::remove_all(dir);
}

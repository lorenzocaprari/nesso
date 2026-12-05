// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef NESSO_MODEL_PATHS_HPP
#define NESSO_MODEL_PATHS_HPP

#include <filesystem>
#include <optional>
#include <vector>

namespace nesso
{

inline constexpr const char *VOCAB_FILENAME = "vocab.txt";
inline constexpr const char *MODEL_FILENAME = "model.onnx";

/// Roots consulted when resolving the default MiniLM directory.
struct ModelDirLookup
{
    std::filesystem::path cwd{std::filesystem::current_path()};
    std::filesystem::path packaged_dir{"/usr/share/nesso"};
};

/// True when dir contains both vocab.txt and model.onnx.
[[nodiscard]] auto ContainsModelFiles(const std::filesystem::path &dir) -> bool;

/// Directories consulted when --model-dir is omitted, in search order. A set
/// NESSO_MODEL_DIR is the only entry, because that path is used even when it is
/// incomplete.
[[nodiscard]] auto ModelDirCandidates(const ModelDirLookup &lookup = {}) -> std::vector<std::filesystem::path>;

/// Default MiniLM directory when --model-dir is omitted:
/// NESSO_MODEL_DIR, cwd/models (if complete), $XDG_DATA_HOME/nesso, then
/// packagedDir.
[[nodiscard]] auto ResolveDefaultModelDir(const ModelDirLookup &lookup = {}) -> std::filesystem::path;

/// File that may hold a stamp-validated SHA-256 of `model_path`. The directory
/// is `$XDG_STATE_HOME/nesso/model-sha256`, or `~/.local/state/nesso/model-sha256`.
/// Empty when neither variable can name a home directory. The file is not created.
[[nodiscard]] auto ModelDigestCachePath(const std::filesystem::path &model_path)
    -> std::optional<std::filesystem::path>;

} // namespace nesso

#endif // NESSO_MODEL_PATHS_HPP

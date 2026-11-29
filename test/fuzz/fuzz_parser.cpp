// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0
// Licensed under the Apache License, Version 2.0. See LICENSE for details.

#include <parser/line_header.hpp>
#include <parser/line_structure.hpp>
#include <parser/log_chunker.hpp>
#include <parser/template_mask.hpp>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <unistd.h>

namespace
{

// Splits `text` and aborts unless header + message is `text`, byte for byte.
auto CheckedSplit(std::string_view text) -> std::size_t
{
    const nesso::parser::LineParts parts = nesso::parser::SplitLogLine(text);
    if (parts.header.data() != text.data() || parts.header.size() + parts.message.size() != text.size() ||
        parts.message.data() != text.data() + parts.header.size() ||
        parts.header.size() > nesso::parser::MAX_HEADER_BYTES)
    {
        std::abort();
    }
    return parts.header.size();
}

// Aborts unless the structured split joins back to `text` and names fields on
// the same cut `SplitLogLine` already returns.
auto CheckedStructure(std::string_view text) -> std::size_t
{
    const nesso::parser::LineStructure structure = nesso::parser::SplitLineStructure(text);
    if (nesso::parser::JoinLineStructure(structure) != text || structure.templ != nesso::parser::MaskTemplate(text) ||
        structure.variables.size() != structure.placeholder_at.size() ||
        structure.parts.header != nesso::parser::SplitLogLine(text).header ||
        structure.parts.message != nesso::parser::SplitLogLine(text).message)
    {
        std::abort();
    }
    const auto inside = [text](std::string_view field) -> bool
    {
        return field.empty() ||
               (field.data() >= text.data() && field.data() + field.size() <= text.data() + text.size());
    };
    if (!inside(structure.fields.time) || !inside(structure.fields.host) || !inside(structure.fields.level) ||
        !inside(structure.fields.process))
    {
        std::abort();
    }
    for (const std::string_view variable : structure.variables)
    {
        if (!inside(variable))
        {
            std::abort();
        }
    }
    return structure.variables.size();
}

auto BytesFrom(const std::uint8_t *data, std::size_t size) -> std::string
{
    if (data == nullptr || size == 0)
    {
        return {};
    }
    return std::string(reinterpret_cast<const char *>(data), size);
}

} // namespace

extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) -> int
{
    const std::string bytes = BytesFrom(data, size);
    volatile std::size_t sink =
        nesso::parser::MaskTemplate(bytes).size() + CheckedSplit(bytes) + CheckedStructure(bytes);

    const auto dir = std::filesystem::temp_directory_path() / ("nesso-fuzz-parser-" + std::to_string(::getpid()));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    for (const char *ext : {".log", ".json", ".jsonl", ".gz"})
    {
        const std::filesystem::path path = dir / (std::string("input") + ext);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        out.close();
        const auto chunks = nesso::parser::Chunker::FromFile(path);
        if (chunks.has_value())
        {
            for (const nesso::parser::ParsedChunk &chunk : *chunks)
            {
                sink = sink + nesso::parser::MaskTemplate(chunk.text).size() + CheckedSplit(chunk.text) +
                       CheckedStructure(chunk.text);
            }
        }
    }

    std::filesystem::remove_all(dir, ec);
    return sink == static_cast<std::size_t>(-1) && bytes.empty() ? 1 : 0;
}

// libFuzzer supplies main. The AFL++ CI job keeps this file-input entry point.
#ifndef NESSO_LIBFUZZER
auto main(int argc, char *argv[]) -> int
{
    if (argc < 2)
    {
        return 1;
    }

    std::ifstream in(argv[1], std::ios::binary);
    if (!in)
    {
        return 0;
    }
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return LLVMFuzzerTestOneInput(reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size());
}
#endif

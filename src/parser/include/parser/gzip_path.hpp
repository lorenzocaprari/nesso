// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#ifndef PARSER_GZIP_PATH_HPP
#define PARSER_GZIP_PATH_HPP

#include <filesystem>
#include <string>

namespace nesso::parser
{

/// True when the final extension is `.gz`, compared without regard to case.
/// Header-only so a target that only needs the name check does not link zlib.
[[nodiscard]] inline auto IsGzipPath(const std::filesystem::path &path) -> bool
{
    std::string extension = path.extension().string();
    for (char &character : extension)
    {
        if (character >= 'A' && character <= 'Z')
        {
            character = static_cast<char>(character - 'A' + 'a');
        }
    }
    return extension == ".gz";
}

} // namespace nesso::parser

#endif // PARSER_GZIP_PATH_HPP
